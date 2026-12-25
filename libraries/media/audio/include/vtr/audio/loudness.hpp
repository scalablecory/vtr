// How loud a sound is, and how high it goes: the meters of `audio-meter` under this name, and
// one call for a whole sound in memory (decision 0247 item 16):
//
//   const auto heard = loudness_of(song);          // in LUFS, as ITU-R BS.1770-6 has it
//   if (heard)
//     apply(song, gain(-16_LUFS - *heard));        // as loud as the next song
//   if (true_peak_of(song) > -1_dB) ...            // between the samples too
#pragma once
#include <algorithm>
#include <array>
#include <cstddef>
#include <expected>
#include <span>
#include <vtr/audio/chain.hpp>
#include <vtr/audio_meter/loudness.hpp>
#include <vtr/audio_meter/meter.hpp>
#include <vtr/audio_meter/true_peak.hpp>

namespace vtr::audio {
using audio_meter::loudness, audio_meter::meter, audio_meter::true_peak;
using audio_meter::speakers, audio_meter::surround_5_1, audio_meter::surround_7_1;

namespace detail {
// The samples of whole frames; what follows the last one is left out.
template <whole_sound Sound>
std::span<const float> whole_frames(const Sound& sound) noexcept {
  const std::span<const float> samples(sound.samples);
  const std::size_t channels = std::max(1u, sound.form().channels);
  return samples.first(samples.size() / channels * channels);
}
template <class Meter>
std::expected<lufs, audio_meter::error> integrated_by(Meter&& heard,
                                                      std::span<const float> samples) noexcept {
  heard.process(samples);
  if (const auto whole = heard.integrated())
    return *whole;
  return std::unexpected(audio_meter::error::no_loudness);
}
} // namespace detail

// The loudness of a whole sound, mono or stereo, its pauses left out. What is no number is
// silence. It takes as long as the sound needs, so it is not for the audio thread; the meter
// it uses takes 26 KB of the stack.
//
// Errors, each with a sentence (`describe`): `no_loudness` for a sound that is too short or too
// quiet, `invalid_rate`, `invalid_channels`, and `unnamed_speakers` for more than two channels,
// which the other form takes. A failure throws nothing.
template <whole_sound Sound>
[[nodiscard]] std::expected<lufs, audio_meter::error> loudness_of(const Sound& sound) noexcept {
  const form like = sound.form();
  if (const auto no = audio_meter::loudness_refused(like))
    return std::unexpected(*no);
  return detail::integrated_by(loudness(layout<2>{like.rate, like.channels}),
                               detail::whole_frames(sound));
}
// The same of a sound with more channels, when the program knows which loudspeaker each is
// for: `loudness_of(film, surround_5_1(film.rate))`. `unnamed_speakers` too when the sound has
// another number of channels, and `invalid_rate` when the rates are not the same.
template <whole_sound Sound, unsigned Channels>
[[nodiscard]] std::expected<lufs, audio_meter::error>
loudness_of(const Sound& sound, const speakers<Channels>& like) noexcept {
  const auto good = [](double weight) { return weight >= 0 && weight <= 100; };
  if (sound.form().rate != like.rate || audio_meter::loudness_refused({like.rate, 1}))
    return std::unexpected(audio_meter::error::invalid_rate);
  if (sound.form().channels != Channels || !std::ranges::all_of(like.weights, good))
    return std::unexpected(audio_meter::error::unnamed_speakers);
  return detail::integrated_by(loudness(like), detail::whole_frames(sound));
}

// The highest place of a whole sound, between its samples too and in any of its channels: 0 is
// full scale, and -120 dB silence or an empty sound. It takes any number of channels.
template <whole_sound Sound>
[[nodiscard]] decibels true_peak_of(const Sound& sound) noexcept {
  const auto samples = detail::whole_frames(sound);
  const std::size_t channels = std::max(1u, sound.form().channels);
  const double rate = sound.form().rate;
  true_peak<1> heard(audio_meter::mono(rate >= 1 && rate <= 1e7 ? rate : 48000));
  for (std::size_t channel = 0; channel < channels; ++channel) {
    std::array<float, 64> piece{};
    std::size_t count = 0;
    for (std::size_t at = channel; at < samples.size(); at += channels) {
      piece[count++] = samples[at];
      if (count == piece.size() || at + channels >= samples.size())
        heard.process(std::span(piece).first(std::exchange(count, 0)));
    }
    heard.finish();
  }
  return heard.read();
}
} // namespace vtr::audio
