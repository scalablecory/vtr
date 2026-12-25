// A sample format in words, as a program shows it to a person.
#pragma once
#include <vtr/audio_sample/convert.hpp>

namespace vtr::audio_sample {
// "24 bits", or "32-bit float".
[[nodiscard]] constexpr const char* name(format encoding) noexcept {
  switch (encoding) {
  case format::pcm_u8:
    return "8 bits";
  case format::pcm_s16:
    return "16 bits";
  case format::pcm_s24:
    return "24 bits";
  case format::pcm_s32:
    return "32 bits";
  case format::float32:
    return "32-bit float";
  case format::float64:
    return "64-bit float";
  }
  return "an unknown format";
}
} // namespace vtr::audio_sample
