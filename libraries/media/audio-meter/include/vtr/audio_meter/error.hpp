// Why a meter refused, in words for the person who runs the program.
#pragma once
#include <cstdint>
#include <vtr/core/failure.hpp>

namespace vtr::audio_meter {
// The first nine are `processor`'s. `invalid_channels`: zero channels, or a channel index
// out of range; `storage`: a short state span; `malformed_frame`: a frame whose size is not
// the channel count; `invalid_state`: a channel state that fails `valid`; `count_overflow`:
// a channel has counted 2^64 - 1 samples.
//
// The others are of the meters that hold their memory. `too_many_channels`: more than there
// is room for; `invalid_rate`: a sample rate that the meter's declaration does not list;
// `unnamed_speakers`: a loudness of more than two channels that no `speakers` names, or
// weights that are negative or no numbers; `no_loudness`: a sound that is shorter than 0.4
// seconds, or never above -70 LUFS.
enum class error : std::uint8_t {
  unbound,
  invalid_channels,
  size_overflow,
  storage,
  alias,
  malformed_frame,
  nonfinite_input,
  invalid_state,
  count_overflow,
  too_many_channels,
  invalid_rate,
  unnamed_speakers,
  no_loudness
};

// What happened and what to look at, in words for the person who runs the program.
[[nodiscard]] constexpr const char* describe(error why) noexcept {
  switch (why) {
  case error::unbound:
    return "the meter is not set up yet";
  case error::invalid_channels:
    return "a meter needs at least one channel";
  case error::size_overflow:
    return "too many channels, or too long a block";
  case error::storage:
    return "the memory given for the meter is too small";
  case error::alias:
    return "two pieces of memory overlap";
  case error::malformed_frame:
    return "a frame has not one sample for each channel";
  case error::nonfinite_input:
    return "a sample is infinite, or not a number";
  case error::invalid_state:
    return "what the meter remembers of the sound is damaged: reset it";
  case error::count_overflow:
    return "the meter has counted as far as it can: reset it";
  case error::too_many_channels:
    return "the sound has more channels than the meter";
  case error::invalid_rate:
    return "this meter does not measure sounds of this sample rate";
  case error::unnamed_speakers:
    return "with more than two channels, it has to be said which loudspeaker each is for";
  case error::no_loudness:
    return "the sound is too quiet or too short to have a loudness";
  }
  return "unknown error";
}

inline constexpr error_domain audio_meter_error_domain{
    "audio-meter",
    [](std::uint16_t detail) noexcept { return describe(static_cast<error>(detail)); }};
constexpr const error_domain& domain_of(error) noexcept { return audio_meter_error_domain; }
constexpr errc to_errc(error) noexcept { return errc::invalid_argument; }
} // namespace vtr::audio_meter
