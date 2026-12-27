// What a block of 10 ms costs on the audio thread: 480 frames of stereo at 48 kHz. The
// sounds that could be slow stand beside the ordinary one: silence, a sound that dies away
// (its numbers become so small that a processor is slow with them, if nothing stops that),
// and one that is no number.
#include <array>
#include <limits>
#include <span>
#include <vtr/audio/chain.hpp>
#include <vtr/audio/limiter.hpp>
#include <vtr/audio/player.hpp>
#include <vtr/audio/room.hpp>
#include <vtr/bench/bench.hpp>

namespace audio = vtr::audio;
using namespace vtr::audio::literals;

namespace {
using block = std::array<float, 960>;

block noise() {
  block made;
  std::uint32_t state = 1;
  for (float& sample : made) {
    state = state * 1664525u + 1013904223u;
    sample = static_cast<float>(static_cast<std::int32_t>(state)) * 0x1p-32F;
  }
  return made;
}
block all(float value) {
  block made;
  made.fill(value);
  return made;
}
auto voice() {
  return audio::chain{audio::stereo(48000), audio::high_pass(80_Hz), audio::peak(3_kHz, 4_dB),
                      audio::compressor{.threshold = -24_dB}, audio::gain(6_dB)};
}
void run(auto& chain, const block& sound, std::uint64_t n) {
  for (std::uint64_t i = 0; i < n; ++i) {
    block out = sound;
    vtr::bench::do_not_optimize(chain.process(out));
    vtr::bench::do_not_optimize(out);
  }
}
struct loop {
  block samples = noise();
  double rate;
  audio::form form() const noexcept { return {rate, 2}; }
};
void play(double rate, std::uint64_t n) {
  const loop sound{.rate = rate};
  audio::player player(audio::stereo(48000));
  if (!player.play(sound, {.again = true}))
    return;
  block out;
  for (std::uint64_t i = 0; i < n; ++i) {
    vtr::bench::do_not_optimize(player.fill(out));
    vtr::bench::do_not_optimize(out);
  }
}
} // namespace

BENCHMARK("audio: 10 ms of stereo through a high-pass", n) {
  audio::chain chain{audio::stereo(48000), audio::high_pass(80_Hz)};
  run(chain, noise(), n);
}
BENCHMARK("audio: 10 ms of stereo through a voice's four effects", n) {
  auto chain = voice();
  run(chain, noise(), n);
}
BENCHMARK("audio: the four effects on silence", n) {
  auto chain = voice();
  run(chain, all(0), n);
}
BENCHMARK("audio: the four effects on a sound that dies away", n) {
  auto chain = voice();
  auto first = noise();
  chain.process(first);
  run(chain, all(0), n);
}
BENCHMARK("audio: the four effects on what is no number", n) {
  auto chain = voice();
  run(chain, all(std::numeric_limits<float>::quiet_NaN()), n);
}
BENCHMARK("audio: the four effects while a filter is changed", n) {
  auto chain = voice();
  const auto sound = noise();
  for (std::uint64_t i = 0; i < n; ++i) {
    block out = sound;
    vtr::bench::do_not_optimize(chain.set<1>(audio::peak(3_kHz, audio::decibels(i % 2 ? 4 : 5))));
    vtr::bench::do_not_optimize(chain.process(out));
    vtr::bench::do_not_optimize(out);
  }
}
BENCHMARK("audio: 10 ms of stereo through a limiter that has work", n) {
  audio::chain chain{audio::stereo(48000), audio::gain(9_dB), audio::limiter{}};
  run(chain, noise(), n);
}
BENCHMARK("audio: 10 ms of stereo through a shelf with its full room", n) {
  audio::chain chain{audio::stereo(48000), with_room(audio::low_shelf(80_Hz, 9_dB))};
  run(chain, noise(), n);
}
BENCHMARK("audio: 10 ms of stereo through a shelf whose room is learned", n) {
  audio::chain chain{audio::stereo(48000),
                     with_room(audio::low_shelf(80_Hz, 9_dB), audio::remembers{.needed = 3_dB},
                               audio::limited_behind{})};
  run(chain, noise(), n);
}
BENCHMARK("audio: a player with a loop of its own rate", n) { play(48000, n); }
BENCHMARK("audio: a player with a loop at 44100", n) { play(44100, n); }
BENCHMARK("audio: a setting that is set already", n) {
  auto chain = voice();
  for (std::uint64_t i = 0; i < n; ++i)
    vtr::bench::do_not_optimize(chain.set<0>(audio::high_pass(80_Hz)));
}
VTR_BENCH_MAIN
