// Why a WAV header was refused, by the reader or by the writer (wav.hpp), and that in words.
#pragma once

namespace vtr::wav {
// `signature`: not RIFF....WAVE; `truncated`: the input ended inside the header, or
// too little RIFF remains for a chunk header; `chunk_bounds`: a chunk (or the RIFF
// size) beyond its container; `missing_format`: data before `fmt `;
// `duplicate_format`: a second `fmt `; `unsupported`: a valid format this library does
// not read; `malformed_format`: an inconsistent or out-of-range format;
// `malformed_data`: data not whole frames, a second data chunk, or a call out of
// order; `size_overflow`: a header the 32-bit RIFF sizes cannot express;
// `short_output`: the header buffer is too small.
enum class error {
  signature,
  truncated,
  chunk_bounds,
  missing_format,
  duplicate_format,
  unsupported,
  malformed_format,
  malformed_data,
  size_overflow,
  short_output
};
// `why` in words for the person who runs the program.
[[nodiscard]] constexpr const char* describe(error why) noexcept {
  switch (why) {
  case error::signature:
    return "this is not a WAV file";
  case error::truncated:
    return "the file ends too early";
  case error::chunk_bounds:
    return "the file is damaged: a part of it is larger than the whole";
  case error::missing_format:
    return "the file is damaged: it does not say what kind of sound it holds";
  case error::duplicate_format:
    return "the file is damaged: it says twice what kind of sound it holds";
  case error::unsupported:
    return "a kind of WAV file that this program does not know: is it compressed?";
  case error::malformed_format:
    return "the file is damaged: what it says about its sound cannot be";
  case error::malformed_data:
    return "the file is damaged: its sound is in pieces, or ends inside a frame";
  case error::size_overflow:
    return "the sound is too long for a WAV file";
  case error::short_output:
    return "there is no room for the file's header";
  }
  return "unknown error";
}
} // namespace vtr::wav
