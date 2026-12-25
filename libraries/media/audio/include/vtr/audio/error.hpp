// Why an effect cannot be had, and where in a chain it stands, in words for the person who
// runs the program.
#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <vtr/core/failure.hpp>

namespace vtr::audio {
// `rate`: a sample rate that is not from 1 to 10,000,000; `channels`: none, or more than
// the chain has room for; `pitch`: a filter at half of the sample rate or above;
// `setting`: a number that an effect cannot have (its declaration says which it can);
// `partial_frame`: a sound whose samples are not whole frames; `other_rate` and
// `other_channels`: a sound that a player for another form cannot play; `memory`: not enough of
// it for a sound at its new rate.
enum class error : std::uint8_t {
  rate,
  channels,
  pitch,
  setting,
  partial_frame,
  other_rate,
  other_channels,
  memory
};

[[nodiscard]] constexpr const char* describe(error why) noexcept {
  switch (why) {
  case error::rate:
    return "a sound cannot have this sample rate";
  case error::channels:
    return "the sound has no channels, or too many";
  case error::pitch:
    return "a filter's pitch is too high for this sample rate: it must be below half of it";
  case error::setting:
    return "a setting of an effect is out of its range";
  case error::partial_frame:
    return "the sound ends inside a frame: a channel has one sample less than another";
  case error::other_rate:
    return "this sound has another sample rate than the player";
  case error::other_channels:
    return "this sound has other channels than the player: it needs as many, or one";
  case error::memory:
    return "there is not enough memory for this sound at its new sample rate";
  }
  return "unknown error";
}

inline constexpr error_domain audio_error_domain{
    "audio", [](std::uint16_t detail) noexcept { return describe(static_cast<error>(detail)); }};
constexpr const error_domain& domain_of(error) noexcept { return audio_error_domain; }
constexpr errc to_errc(error why) noexcept {
  return why == error::memory ? errc::no_buffer_space : errc::invalid_argument;
}

// What `chain_for` and `apply` could not make, and of which effect.
struct refusal {
  error why{};
  unsigned place = 0; // the effect's, the first being 0; 0 too where it is about the sound
  std::array<char, 160> text{}; // a sentence, ending in a zero
};
// The sentence, which lives in `why`: "the high shelf at 8000 Hz needs more than 16000
// samples a second, and this sound has 11025".
[[nodiscard]] constexpr const char* describe(const refusal& why) noexcept {
  return why.text.data();
}
} // namespace vtr::audio
