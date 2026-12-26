// The bass knob that moves by itself with each blow of a drum: where it is while a blow rings,
// and how far a program has to turn the music down for it.
#include <cmath>
#include <cstdio>
#include <span>
#include <vector>
#include <vtr/audio/chain.hpp>
#include <vtr/contour/moving.hpp>

namespace {
constexpr double rate = 48000;

// Two seconds of a deep drum, two blows in each.
std::vector<float> drum() {
  std::vector<float> sound;
  for (int i = 0; i < 2 * 48000; ++i) {
    const double since = std::fmod(i / rate, 0.5);
    sound.push_back(static_cast<float>(0.5 * std::exp(-since / 0.2) *
                                       std::sin(2 * 3.141592653589793 * 50 * since)));
  }
  return sound;
}
} // namespace

int main() {
  // guide: chain
  namespace contour = vtr::contour;
  const contour::moving rings{.bass = 0.8, .movement = 1};
  vtr::audio::chain sound{vtr::audio::mono(rate),
                          vtr::audio::gain(-contour::room_for_any_movement(rings)), rings};
  // guide: end
  auto song = drum();
  const auto half = std::span(song).first(song.size() / 2);
  sound.process(half);
  // guide: turn
  if (!sound.set(contour::moving{.bass = 0.8, .movement = -1})) // as it hits
    return 1;
  // guide: end
  sound.process(std::span(song).subspan(half.size()));

  // The filter alone says where the knob is, for a display.
  std::puts("after a blow   50 ms  100 ms  200 ms  300 ms  400 ms");
  for (const double movement : {1.0, 0.5, 0.0, -0.5, -1.0}) {
    contour::movement_filter<1> filter;
    if (!filter.start({.bass = 0.8, .movement = movement}, rate, 1))
      return 1;
    std::printf("%4.1f        ", movement);
    int at = 0;
    for (const float sample : drum()) {
      double frame = static_cast<double>(sample);
      filter.process({&frame, 1});
      const int since = at++ - 72000; // the last blow
      if (since == 2400 || since == 4800 || since == 9600 || since == 14400 || since == 19200)
        std::printf("  %6.2f", filter.place());
    }
    std::puts("");
  }

  std::puts("\nroom           yellow  orange  red");
  const auto line = [](const char* name, auto room_of) {
    std::printf("%s  %6.1f  %6.1f  %4.1f\n", name, room_of(0.6), room_of(0.8), room_of(1.0));
  };
  line("still        ", [](double bass) { return room(contour::enhancer{bass}).value; });
  line("half, rings  ",
       [](double bass) { return room(contour::moving{.bass = bass, .movement = 0.5}).value; });
  line("half, hits   ",
       [](double bass) { return room(contour::moving{.bass = bass, .movement = -0.5}).value; });
  line("any movement ",
       [](double bass) { return room_for_any_movement(contour::moving{.bass = bass}).value; });
}
