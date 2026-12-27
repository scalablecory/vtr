// The knobs of an effect by their names: for the sliders of a window, and to read them from a
// file of settings.
#include <iostream>
#include <string_view>
#include <tuple>
#include <vtr/audio_effect/effect.hpp>

namespace audio = vtr::audio;
namespace audio_effect = vtr::audio_effect;

struct speech {
  static constexpr audio_effect::about about{
      .id = "c1b0f7a4-0c1b-4d1f-8f52-2f7d8a1e6b33", .name = "Speech", .maker = "Example"};
  double louder = 6; // decibels
  bool even = true;
  static constexpr auto knobs =
      audio_effect::knobs(&speech::louder, "louder", 0, 12, &speech::even, "even");

  auto effects() const {
    return std::tuple{
        audio::compressor{.threshold = audio::decibels(-24), .ratio = even ? 4.0 : 1.0},
        audio::gain(audio::decibels(louder))};
  }
};

// guide: names
void show(const speech& now) {
  for (const auto& knob : speech::knobs) {
    std::cout << knob.name << ": " << knob.get(now);
    if (knob.number != nullptr) // and otherwise a switch, 0 or 1
      std::cout << ", from " << knob.least << " to " << knob.most;
    std::cout << '\n';
  }
}

// Whether there is a knob of this name.
bool put(speech& now, std::string_view name, double value) {
  for (const auto& knob : speech::knobs)
    if (knob.name == name) {
      knob.put(now, value);
      return true;
    }
  return false;
}
// guide: end

int main() {
  speech now;
  show(now);
  if (!put(now, "louder", 40) || !put(now, "even", 0))
    return 1;
  if (!put(now, "lauder", 3))
    std::cout << "no knob \"lauder\"\n";
  show(now);
}
