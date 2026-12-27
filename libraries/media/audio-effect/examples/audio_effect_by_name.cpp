// The knobs of an effect by their names: for the sliders of a window, and to read them from a
// file of settings.
#include <array>
#include <iostream>
#include <string_view>
#include <tuple>
#include <vtr/audio_effect/effect.hpp>

namespace audio = vtr::audio;
namespace audio_effect = vtr::audio_effect;

// guide: choice
enum class place { room, train };
constexpr std::array<std::string_view, 2> place_names{"room", "train"};

struct speech {
  static constexpr audio_effect::about about{
      .id = "c1b0f7a4-0c1b-4d1f-8f52-2f7d8a1e6b33", .name = "Speech", .maker = "Example"};
  double louder = 6; // decibels
  bool even = true;
  place heard_in = place::room;
  static constexpr auto knobs =
      audio_effect::knobs(&speech::louder, "louder", 0, 12, &speech::even, "even",
                          audio_effect::choice<&speech::heard_in>("heard in", place_names));
  // guide: end

  auto effects() const {
    const double soft = heard_in == place::train ? -40 : -24; // what is above it is held
    return std::tuple{
        audio::compressor{.threshold = audio::decibels(soft), .ratio = even ? 4.0 : 1.0},
        audio::gain(audio::decibels(louder))};
  }
};

// guide: names
void show(const speech& now) {
  for (const auto& knob : speech::knobs) {
    std::cout << knob.name << ": " << knob.get(now);
    if (knob.number != nullptr)
      std::cout << ", from " << knob.least << " to " << knob.most;
    else if (knob.on != nullptr)
      std::cout << ", a switch";
    for (std::size_t place = 0; place < knob.names.size(); ++place) // a choice
      std::cout << ", " << place << " is " << knob.names[place];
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
  if (!put(now, "louder", 40) || !put(now, "even", 0) || !put(now, "heard in", 1))
    return 1;
  if (!put(now, "lauder", 3))
    std::cout << "no knob \"lauder\"\n";
  show(now);
}
