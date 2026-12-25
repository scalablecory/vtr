// How loud a sound is to people, in LUFS, as ITU-R BS.1770-6 (December 2026) measures it:
//
//   loudness heard(stereo(48000));
//   heard.process(block);                    // each block, whole frames
//   if (const auto now = heard.momentary())  // the last 0.4 seconds
//
// `integrated` is the number that a streaming service asks for: all of the sound so far,
// without its pauses. LUFS and the standard's LKFS are the same unit.
//
// All memory is inside. A stereo one takes 26 KB, 8 of them for rates above 48 kHz, which
// `loudness<2, 48000>` does without. `process` and the readings are for the audio thread:
// they allocate nothing, take no lock and throw nothing. An object belongs to one thread at
// a time. The same sound gives the same numbers whatever blocks it comes in.
#pragma once
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <span>
#include <type_traits>
#include <utility>
#include <vtr/audio_meter/detail/weighting.hpp>
#include <vtr/audio_meter/error.hpp>
#include <vtr/audio_sample/layout.hpp>
#include <vtr/audio_sample/units.hpp>
#include <vtr/core/failure.hpp>
#include <vtr/core/panic.hpp>

namespace vtr::audio_meter {
using audio_sample::form, audio_sample::layout, audio_sample::lufs;
using audio_sample::mono, audio_sample::stereo;

// Which loudspeaker each channel is for, as what the standard weighs it with: 1 in front,
// 1.41 at the sides, and 0 for the bass effects, which do not count. A program may write its
// own.
template <unsigned Channels>
struct speakers {
  double rate;
  std::array<double, Channels> weights;
};
// In the order of a WAV file: left, right, centre, bass effects, then the two at the sides
// (at 60 to 120 degrees), or for 7.1 the two behind and the two at the sides.
constexpr speakers<6> surround_5_1(double rate) noexcept {
  return {rate, {1, 1, 1, 0, 1.41, 1.41}};
}
constexpr speakers<8> surround_7_1(double rate) noexcept {
  return {rate, {1, 1, 1, 0, 1, 1, 1.41, 1.41}};
}

// The quietest number that `momentary` and `short_term` give, digital silence included.
inline constexpr double quietest = -120;

// Why a sound of this form can have no loudness, if it cannot: `invalid_rate` for a rate that
// is not from 8000 to 192,000, `invalid_channels` for no channels, `unnamed_speakers` for
// more than two.
[[nodiscard]] constexpr std::optional<error> loudness_refused(form like) noexcept {
  if (!(like.rate >= 8000 && like.rate <= 192000))
    return error::invalid_rate;
  if (like.channels == 0)
    return error::invalid_channels;
  if (like.channels > 2)
    return error::unnamed_speakers;
  return std::nullopt;
}

// The loudness of a sound as it goes by, with room for `Room` channels and for rates up to
// `MostRate`.
template <unsigned Room, unsigned MostRate = 192000>
class loudness {
  static_assert(Room > 0, "a loudness needs room for a channel");
  static_assert(MostRate >= 8000 && MostRate <= 192000, "a rate from 8000 to 192000");

public:
  // One channel or two, each of the weight 1: a sound in one channel measures 3 dB less
  // than the same in both.
  // Throws: `invalid_argument` with an error of `loudness_refused`, `too_many_channels` for
  // more than there is room for, or `invalid_rate` for a rate above `MostRate`.
  explicit loudness(layout<Room> like) {
    if (const auto no = loudness_refused({like.rate, like.channels}))
      raise<invalid_argument>(*no);
    if (like.channels > Room)
      raise<invalid_argument>(error::too_many_channels);
    weights_.fill(1);
    start(like.rate, like.channels);
  }
  // Any number of channels, each with its weight.
  // Throws: `invalid_argument` with `invalid_rate`, or with `unnamed_speakers` for a weight
  // that is not from 0 to 100.
  explicit loudness(const speakers<Room>& like) : weights_(like.weights) {
    if (const auto no = loudness_refused({like.rate, 1}))
      raise<invalid_argument>(*no);
    for (const double weight : weights_)
      if (!(weight >= 0 && weight <= 100))
        raise<invalid_argument>(error::unnamed_speakers);
    start(like.rate, Room);
  }
  // The first of the two for a sound whose form comes from a file, and for a program that is
  // built without exceptions: what the constructor would throw, as a value.
  [[nodiscard]] static std::expected<loudness, error> of(layout<Room> like) noexcept {
    if (const auto no = loudness_refused({like.rate, like.channels}))
      return std::unexpected(*no);
    if (like.channels > Room)
      return std::unexpected(error::too_many_channels);
    if (like.rate > MostRate)
      return std::unexpected(error::invalid_rate);
    return std::expected<loudness, error>(std::in_place, checked{}, like);
  }
  // For `of` only.
  class checked {
    friend class loudness;
    checked() = default;
  };
  loudness(checked, layout<Room> like) noexcept {
    weights_.fill(1);
    prepare(like.rate, like.channels);
  }

  // Hears a block and returns how many of its samples were no numbers, and silence here.
  // `block` is whole frames, the channels side by side: anything else is a mistake of the
  // program, and panics.
  std::size_t process(std::span<const float> block) noexcept {
    VTR_ASSERT(block.size() % channels_ == 0);
    std::size_t replaced = 0;
    while (!block.empty()) {
      const auto left = static_cast<std::size_t>(end_of(steps_ + 1) - frames_);
      const std::size_t frames = std::min({left, piece_frames, block.size() / channels_});
      for (unsigned channel = 0; channel < channels_; ++channel)
        replaced += hear(block.first(frames * channels_), channel);
      block = block.subspan(frames * channels_);
      frames_ += frames;
      if (frames == left)
        end_step();
    }
    return replaced;
  }

  // The loudness of the last 0.4 seconds, new at every hundredth of a second; `nullopt`
  // until so much was heard. Never below `quietest`.
  [[nodiscard]] std::optional<lufs> momentary() const noexcept { return last(momentary_steps); }
  // The same of the last 3 seconds, for a slower needle.
  [[nodiscard]] std::optional<lufs> short_term() const noexcept { return last(short_steps); }
  // The loudness of all that was heard, new at every tenth of a second. What is not above
  // -70 LUFS does not count, nor what is 10 dB below the rest. `nullopt` until 0.4 seconds
  // were louder than -70 LUFS.
  [[nodiscard]] std::optional<lufs> integrated() const noexcept {
    double power = 0, count = 0;
    for (const auto& one : heard_) {
      power += one.power;
      count += static_cast<double>(one.count);
    }
    if (count == 0)
      return std::nullopt;
    const double gate = 0.1 * power / count; // 10 dB less
    power = count = 0;
    for (const auto& one : heard_)
      if (one.power > gate * static_cast<double>(one.count)) {
        power += one.power;
        count += static_cast<double>(one.count);
      }
    return level(power / count);
  }

  // Forgets what was heard, for the next song.
  void reset() noexcept {
    channel_.fill({});
    recent_.fill(0);
    heard_.fill({});
    frames_ = steps_ = 0;
  }
  [[nodiscard]] audio_sample::form form() const noexcept { return {rate_, channels_}; }

private:
  static constexpr std::size_t piece_frames = 64;
  // Steps of 10 ms: the EBU's test 14 starts its tones at any multiple of 20 ms.
  static constexpr std::size_t momentary_steps = 40, short_steps = 300;
  // The blocks of `integrated` are 0.4 seconds long, and each begins 0.1 after the last.
  static constexpr std::size_t block_every = 10;
  // They are summed in classes of 0.1 dB, from -70 LUFS to +30, the last one without an end.
  // Each has its exact power, so that only in the one class where the relative gate falls
  // blocks can be on the wrong side of it.
  static constexpr double absolute_gate = -70, classes_each_db = 10;
  static constexpr std::size_t classes = 1000;
  static constexpr double nothing = 1e-60; // below it a filter's state is set to zero
  // A tap below it is 0 but for rounding: every second one at 96 kHz, every fourth at 192.
  static constexpr double no_tap = 1e-16;
  static constexpr std::size_t half_room = detail::low_pass_half(MostRate);

  struct blocks {
    double power = 0;
    std::uint64_t count = 0;
  };
  // The samples that the low-pass still needs, and those of a piece after them.
  struct past_samples {
    std::array<float, 2 * half_room + piece_frames> samples{};
  };
  struct no_past {};
  // What is remembered of a channel. `power` is the sum of this step so far.
  struct channel_state {
    signal_filter::section_state head{}, bass{};
    double power = 0;
    [[no_unique_address]] std::conditional_t<(half_room > 0), past_samples, no_past> past{};
  };
  struct taps {
    std::array<double, half_room + 1> away{}; // from the middle outwards
  };
  struct no_taps {};

  void start(double rate, unsigned channels) {
    if (rate > MostRate)
      raise<invalid_argument>(error::invalid_rate);
    prepare(rate, channels);
  }
  // For a rate up to `MostRate`.
  void prepare(double rate, unsigned channels) noexcept {
    rate_ = rate;
    channels_ = channels;
    head_ = rate == detail::table_rate ? detail::table_head : detail::head_at(rate);
    bass_ = rate == detail::table_rate ? detail::table_bass : detail::bass_at(rate);
    if constexpr (half_room > 0) {
      half_ = detail::low_pass_half(rate);
      for (std::size_t i = 0; half_ > 0 && i <= half_; ++i)
        low_pass_.away[i] = detail::low_pass_tap(i, half_, rate);
    }
  }

  // How many frames so many steps are, to the nearest one.
  [[nodiscard]] std::uint64_t end_of(std::uint64_t steps) const noexcept {
    return static_cast<std::uint64_t>(static_cast<double>(steps) * rate_ / 100 + 0.5);
  }

  // At most 64 frames, of one channel.
  std::size_t hear(std::span<const float> piece, unsigned channel) noexcept {
    std::array<double, piece_frames> memory; // NOLINT: written before it is read
    const auto samples = std::span(memory).first(piece.size() / channels_);
    std::size_t replaced = 0;
    for (std::size_t i = 0; i < samples.size(); ++i) {
      const double sample = static_cast<double>(piece[i * channels_ + channel]);
      const bool good = fmath::isfinite(sample);
      replaced += good ? 0 : 1;
      samples[i] = good ? sample : 0;
    }
    auto& state = channel_[channel];
    if constexpr (half_room > 0)
      if (half_ > 0)
        low_pass(samples, state.past.samples);
    double power = state.power;
    for (const double sample : samples) {
      const auto head = signal_filter::evaluate(head_, state.head, sample);
      const auto bass = signal_filter::evaluate(bass_, state.bass, head.output);
      state.head = head.next;
      state.bass = bass.next;
      power += bass.output * bass.output;
    }
    state.power = power;
    return replaced;
  }

  void low_pass(std::span<double> samples, std::span<float> past) const noexcept {
    const std::size_t before = 2 * half_;
    for (std::size_t i = 0; i < samples.size(); ++i)
      past[before + i] = static_cast<float>(samples[i]);
    // Tap by tap over the piece, and not sample by sample: each sample's sum has the same
    // terms in the same order, and the compiler can work on several samples at once.
    const auto middle = past.subspan(half_, samples.size());
    for (std::size_t i = 0; i < samples.size(); ++i)
      samples[i] = low_pass_.away[0] * static_cast<double>(middle[i]);
    for (std::size_t away = 1; away <= half_; ++away) {
      const double tap = low_pass_.away[away];
      if (fmath::fabs(tap) < no_tap)
        continue;
      const auto after = past.subspan(half_ + away, samples.size());
      const auto earlier = past.subspan(half_ - away, samples.size());
      for (std::size_t i = 0; i < samples.size(); ++i)
        samples[i] += tap * (static_cast<double>(after[i]) + static_cast<double>(earlier[i]));
    }
    for (std::size_t i = 0; i < before; ++i)
      past[i] = past[samples.size() + i];
  }

  void end_step() noexcept {
    double power = 0;
    for (unsigned channel = 0; channel < channels_; ++channel) {
      auto& state = channel_[channel];
      power += weights_[channel] * state.power;
      state.power = 0;
      for (double* const kept : {&state.head.z1, &state.head.z2, &state.bass.z1, &state.bass.z2})
        *kept = fmath::fabs(*kept) < nothing ? 0 : *kept;
    }
    recent_[static_cast<std::size_t>(steps_ % short_steps)] = power;
    ++steps_;
    if (steps_ < momentary_steps || steps_ % block_every != 0)
      return;
    const double block = power_of_last(momentary_steps), above = level(block).value - absolute_gate;
    if (!(above > 0))
      return;
    const double place = std::min(above * classes_each_db, static_cast<double>(classes - 1));
    auto& one = heard_[static_cast<std::size_t>(place)];
    one.power += block;
    ++one.count;
  }

  // The mean over the last steps, of which there are so many.
  [[nodiscard]] double power_of_last(std::size_t steps) const noexcept {
    double sum = 0;
    for (std::size_t i = steps; i > 0; --i)
      sum += recent_[static_cast<std::size_t>((steps_ - i) % short_steps)];
    return sum / static_cast<double>(end_of(steps_) - end_of(steps_ - steps));
  }
  [[nodiscard]] std::optional<lufs> last(std::size_t steps) const noexcept {
    if (steps_ < steps)
      return std::nullopt;
    return level(power_of_last(steps));
  }
  // Equation 2 of the standard.
  static lufs level(double power) noexcept {
    constexpr double decibels_each_log = 4.3429448190325182765; // 10 / ln 10
    return lufs(power > 0 ? std::max(quietest, -0.691 + decibels_each_log * fmath::log(power))
                          : quietest);
  }

  std::array<double, Room> weights_{};
  double rate_ = 0;
  std::size_t half_ = 0; // how far the low-pass reaches at this rate; 0 is none
  unsigned channels_ = 1;
  detail::section head_, bass_;
  [[no_unique_address]] std::conditional_t<(half_room > 0), taps, no_taps> low_pass_{};
  std::array<channel_state, Room> channel_{};
  std::array<double, short_steps> recent_{}; // the power of each step, the oldest replaced
  std::array<blocks, classes> heard_{};      // the blocks of `integrated`
  std::uint64_t frames_ = 0, steps_ = 0;     // heard so far, and steps that are complete
};
template <unsigned Room>
loudness(layout<Room>) -> loudness<Room>;
template <unsigned Room>
loudness(speakers<Room>) -> loudness<Room>;
} // namespace vtr::audio_meter
