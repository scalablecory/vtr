// An effect with two knobs, at work in a player of one's own: one thread plays, and another
// turns.
#include <cmath>
#include <cstdio>
#include <span>
#include <thread>
#include <tuple>
#include <vector>
#include <vtr/audio_effect/effect.hpp>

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

namespace {
double loudest(std::span<const float> block) {
  float most = 0;
  for (const float sample : block)
    most = std::fmax(most, std::fabs(sample));
  return 20 * std::log10(most);
}
// A second of a soft, deep tone, as a sound card would ask for it. The last blocks' level.
double play(audio_effect::running<warm>& effect) {
  double level = 0;
  std::vector<float> block(2 * 480);
  for (int n = 0, frame = 0; n < 100; ++n) {
    for (std::size_t i = 0; i < block.size(); i += 2, ++frame)
      block[i] = block[i + 1] = 0.02F * std::sin(0.0065449847F * static_cast<float>(frame % 960));
    effect.process(block);
    if (n >= 90)
      level = n == 90 ? loudest(block) : std::fmax(level, loudest(block));
  }
  return level;
}
void show(const char* what, double level) { std::printf("%-20s %5.1f dB\n", what, level); }
} // namespace

int main() {
  audio_effect::running<warm> effect({.rate = 48000, .channels = 2});
  show("as it begins", play(effect));

  std::thread hand([&] { (void)effect.turn({.knobs = {.bass = 12}}); });
  hand.join();
  show("more bass", play(effect));

  (void)effect.turn({.knobs = {.bass = 12}, .strength = 0.5});
  show("half as strong", play(effect));

  (void)effect.turn({.knobs = {.bass = 12}, .strength = 0.5, .on = false});
  show("off", play(effect));

  const audio_effect::running<warm> cinema({.rate = 48000, .channels = 16});
  if (const auto* why = cinema.refused())
    std::printf("in a cinema: %s\n", describe(*why));
}
