// Compiled only in the freestanding profile: the calls of the audio libraries, which are
// templates that no compiled library instantiates, on the preset's pointer width, and
// without a heap: nothing here includes a container.
#include <cstddef>
#include <span>
#include <vtr/audio/chain.hpp>
#include <vtr/audio_sample/decoder.hpp>
#include <vtr/audio_sample/dither.hpp>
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

  const auto hum = vtr::filter_design::notch(500, {.hz = 50, .q = 5});
  const auto curve = vtr::gain_curve::leveler::prepare({.makeup_db = 6});
  if (!hum || !curve)
    return false;
  vtr::signal_filter::chain<1> heart{*hum};
  vtr::signal_envelope::follower needle(500, {});
  return good && curve->gain(needle.follow(heart(measured))) > 0 &&
         vtr::filter_design::response_db(*hum, 500, 50) < -60;
}
