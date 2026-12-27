// A radio with more bass, for an evening: it learns how much room its music really needs, gets
// louder in the pauses, and lets nothing crackle.
#include <array>
#include <cmath>
#include <cstdio>
#include <vtr/audio/limiter.hpp>
#include <vtr/audio/room.hpp>
#include <vtr/audio_sample/sound.hpp>

namespace audio = vtr::audio;
using namespace vtr::audio::literals;

namespace {
constexpr struct {
  const char* name;
  double bass, voice; // how high their waves go, 1 being all there is
} evening[]{{"the news", 0.05, 0.4},
            {"a quiet song", 0.3, 0.3},
            {"a guitar", 0.2, 0.4},
            {"a loud song", 0.6, 0.3},
            {"the weather", 0.05, 0.4}};
} // namespace

int main() {
  // guide: room
  const auto warm = audio::low_shelf(200_Hz, 9_dB);
  audio::chain radio{audio::mono(48000), with_room(warm, audio::remembers{}), audio::limiter{}};
  // guide: end
  std::array<float, 480> block; // a hundredth of a second
  double at = 0;
  for (const auto& [name, bass, voice] : evening) {
    float highest = 0;
    const audio::room_left first = radio.running<0>().now();
    for (int n = 0; n < 9000; ++n) { // a minute and a half
      for (float& sample : block) {
        at += 1. / 48000;
        sample = float(bass * std::sin(314 * at) + voice * std::sin(6283 * at));
      }
      radio.process(block);
      for (const float sample : block)
        highest = std::max(highest, std::fabs(sample));
    }
    // guide: now
    const audio::room_left now = radio.running<0>().now();
    std::printf("%-13s %4.1f dB softer at first, %4.1f at the end; the last hour needed %4.1f\n",
                name, first.left.value, now.left.value, now.needed->value);
    // guide: end
    if (highest > 1)
      std::printf("  and it crackled\n");
    block = {};
    for (int n = 0; n < 250; ++n) { // two seconds and a half without a sound
      block = {};
      radio.process(block);
    }
  }

  vtr::audio_sample::sound song;
  song.rate = 48000;
  song.channels = 1;
  for (int n = 0; n < 48000; ++n)
    song.samples.push_back(float(0.6 * std::sin(314 * n / 48000.)));
  // guide: song
  const auto needed = audio::needed_by(song, warm);
  if (!needed || !audio::apply(song, audio::gain(-*needed), warm))
    std::printf("this song cannot have more bass\n");
  // guide: end
  else
    std::printf("a recording needs %.1f dB, and is as loud as it can be\n", needed->value);
}
