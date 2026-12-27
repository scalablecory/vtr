// Compiled only in the freestanding profile: the calls of the audio libraries, which are
// templates that no compiled library instantiates, on the preset's pointer width, and
// without a heap: nothing here includes a container.
#include <cstddef>
#include <span>
#include <vtr/audio/band.hpp>
#include <vtr/audio/chain.hpp>
#include <vtr/audio/limiter.hpp>
#include <vtr/audio/loudness.hpp>
#include <vtr/audio/player.hpp>
#include <vtr/audio/rate.hpp>
#include <vtr/audio/room.hpp>
#include <vtr/audio_effect/effect.hpp>
#include <vtr/audio_effect/wave_format.hpp>
#include <vtr/audio_sample/decoder.hpp>
#include <vtr/audio_sample/dither.hpp>
#include <vtr/audio_transition/switcher.hpp>
#include <vtr/contour/enhancer.hpp>
#include <vtr/contour/moving.hpp>
#include <vtr/filter_design/named.hpp>
#include <vtr/filter_design/response.hpp>
#include <vtr/gain_curve/leveler.hpp>
#include <vtr/signal_envelope/follower.hpp>
#include <vtr/signal_filter/chain.hpp>
#include <vtr/wav/input.hpp>
#include <vtr/wav/output.hpp>

namespace {

namespace audio = vtr::audio;
namespace wav = vtr::wav;
using namespace vtr::audio::literals;

// Stands for a flash chip that a recording goes to.
struct chip {
  std::size_t taken = 0;
  std::expected<void, wav::file_error> write(std::span<const std::byte> bytes) noexcept {
    taken += bytes.size();
    return {};
  }
  std::expected<void, wav::file_error> rewrite(std::span<const std::byte>) noexcept { return {}; }
};

// A sound that stands in the flash.
struct chime {
  std::span<const float> samples;
  audio::form form() const noexcept { return {48000, 1}; }
};

// An effect with a knob, which another thread or an interrupt's task turns.
struct warm {
  static constexpr vtr::audio_effect::about about{
      .id = "8d2f6b7a-51c3-4e0f-a7d4-3b9c1e5f7a60", .name = "Warm", .maker = "Probe"};
  double bass = 3;
  static constexpr auto knobs = vtr::audio_effect::knobs(&warm::bass, "bass", 0, 6);
  auto effects() const { return std::tuple{audio::low_shelf(200_Hz, audio::decibels(bass))}; }
};

} // namespace

bool audio_probe(std::span<const std::byte> file, std::span<float> room, double measured);
bool audio_probe(std::span<const std::byte> file, std::span<float> room, double measured) {
  audio::chain voice{audio::stereo(48000), audio::high_pass<4>(80_Hz),
                     audio::compressor{.threshold = -24_dB, .attack = audio::duration(0.005)},
                     audio::gain(6_dB)};
  bool good = voice.process(room) == 0 && voice.set(audio::gain(3_dB)).has_value();
  voice.set_strength(0.5);

  auto song = wav::input<wav::bytes_source>::open(wav::bytes_source(file));
  if (!song)
    return false;
  auto clean = audio::chain_for(*song, audio::notch(50_Hz), audio::low_shelf(200_Hz, 3_dB));
  auto take = wav::output<chip>::open({}, song->form(), {.format = wav::pcm16});
  if (!clean || !take)
    return false;
  const auto block = song->read(room);
  good = good && block && clean->process(*block) == 0 && take->write(*block) && take->finish();

  audio::loudness<2, 48000> loud(audio::stereo(48000));
  audio::true_peak peak(audio::stereo(48000));
  audio::meter level(audio::stereo(48000));
  good = good && loud.process(*block) + peak.process(*block) + level.process(*block) == 0 &&
         (loud.momentary() || loud.integrated() || peak.read() > -20_dB ||
          level.read(0).rms_db() > -20);

  static constexpr float beep[]{0, 0.5F, 0, -0.5F};
  const chime sound{beep};
  audio::player bell(audio::stereo(48000));
  using vtr::contour::orange;
  audio::chain box{audio::stereo(48000), audio::gain(-vtr::contour::room(orange)), orange,
                   audio::hold_back(60_Hz, {.threshold = -25_dB, .ratio = 3})};
  good = good && bell.play(sound, {.again = true}) && bell.fade_to(sound, audio::duration(1)) &&
         bell.fill(room) == 0 && box.process(room) == 0 &&
         box.set(vtr::contour::enhancer{.bass = 0.1, .treble = 1}).has_value();
  constexpr vtr::contour::moving rings{.bass = 0.8, .movement = 1};
  audio::chain drum{audio::stereo(48000), audio::gain(-room_for_any_movement(rings)), rings};
  good = good && drum.process(room) == 0 &&
         drum.set(vtr::contour::moving{.bass = 0.8, .movement = -1}).has_value();

  audio::chain learns{audio::stereo(48000),
                      with_room(audio::low_shelf(80_Hz, 9_dB), audio::chosen{}), audio::limiter{}};
  good = good && learns.process(room) == 0 && !learns.running<0>().needed() &&
         learns.set<0>(with_room(audio::low_shelf(80_Hz, 6_dB), audio::chosen{})).has_value();

  vtr::audio_effect::running<warm> knobs({.rate = 48000, .channels = 2});
  const auto told = vtr::audio_effect::read_wave_format(file);
  good =
      good && !knobs.turn({.strength = 0.5}) && !knobs.process(room) && told && told->channels == 2;

  audio::player<2, audio::same_rate> small(audio::stereo(48000));
  audio::chain call{audio::stereo(8000), audio::to_rate(48_kHz), audio::limiter{}};
  const auto step = call.process(*block, room);
  good = good && small.play(sound) && small.fill(room) == 0 && step.taken <= block->size() &&
         call.end(room) + call.needed(480) > 0;

  const auto hum = vtr::filter_design::notch(500, {.hz = 50, .q = 5});
  const auto curve = vtr::gain_curve::leveler::prepare({.makeup_db = 6});
  if (!hum || !curve)
    return false;
  vtr::audio_transition::switcher<1, 2, vtr::audio_transition::shape::equal_power> radio;
  good = good && radio.play({*hum}) && radio.process(room);
  vtr::signal_filter::chain<1> heart{*hum};
  vtr::signal_envelope::follower needle(500, {});
  return good && curve->gain(needle.follow(heart(measured))) > 0 &&
         vtr::filter_design::response_db(*hum, 500, 50) < -60;
}
