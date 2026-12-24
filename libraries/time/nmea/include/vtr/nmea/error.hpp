// Why a sentence's fields could not be decoded, and that in words. Why a sentence was rejected
// before is `reject` (framer.hpp), and why one could not be written `write_error` (writer.hpp).
#pragma once

#include <cstdint>

namespace vtr::nmea {

// What is wrong with a sentence that a decoder was given.
enum class errc : std::uint8_t {
  bad_address,    // not 5 upper-case letters or digits, or 'P' and fewer than 3 more
  wrong_sentence, // a decoder was given another sentence type
  too_few_fields, // a field the sentence requires is missing
  bad_value,      // a field's text is not in its format
  out_of_range,   // a field is in its format but its value is out of range
};

// `why` in words for the person who runs the program.
[[nodiscard]] constexpr const char* describe(errc why) noexcept {
  switch (why) {
  case errc::bad_address:
    return "the sentence does not begin with a name";
  case errc::wrong_sentence:
    return "this is another kind of sentence";
  case errc::too_few_fields:
    return "the sentence is too short: a value that it must have is missing";
  case errc::bad_value:
    return "a value in the sentence is not written as it must be";
  case errc::out_of_range:
    return "a value in the sentence is too large or too small to be true";
  }
  return "unknown error";
}

} // namespace vtr::nmea
