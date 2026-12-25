// What the codec's encoders, decoders, formatters and the command parser report.
#pragma once

#include <cstddef>
#include <cstdint>
#include <expected>

namespace vtr::hatproto {

enum class error : std::uint8_t {
  no_room,      // the output buffer is too small
  too_long,     // a payload over max_payload, or a sentence over 82 characters
  truncated,    // the payload ends inside a field
  trailing,     // bytes follow the payload's last field
  bad_count,    // a count over its maximum, or one the remaining length disagrees with
  bad_value,    // an enumeration, flag or range a field must lie in
  bad_syntax,   // a text line that is not a well-formed $PVTRC sentence
  bad_checksum, // a text line whose checksum does not match
  another_kind, // a record, sound for all we know, of another type than the one asked for
};

// What happened and what to look at, in words for the person who runs the program.
[[nodiscard]] constexpr const char* describe(error why) noexcept {
  switch (why) {
  case error::no_room:
    return "there is no room for the message";
  case error::too_long:
    return "the message is too long to be sent in one piece";
  case error::truncated:
    return "the message ends too early";
  case error::trailing:
    return "the message goes on after its end: do both sides have the same version?";
  case error::bad_count:
    return "the message says that it holds more or less than it does";
  case error::bad_value:
    return "a value in the message cannot be: do both sides have the same version?";
  case error::bad_syntax:
    return "this line is not a message of the board";
  case error::bad_checksum:
    return "the line was damaged on its way";
  case error::another_kind:
    return "this is a message of another kind";
  }
  return "unknown error";
}

// Why the board refused a request: the byte its error reply carries (payloads.hpp).
enum class fault : std::uint8_t {
  bad_crc = 1,
  unknown_type = 2,
  bad_argument = 3,
  busy = 4,
  update_failed = 5,
};

// The same in words for the person who runs the program.
[[nodiscard]] constexpr const char* describe(fault why) noexcept {
  switch (why) {
  case fault::bad_crc:
    return "the request was damaged on its way to the board";
  case fault::unknown_type:
    return "the board does not know this request: is its firmware older?";
  case fault::bad_argument:
    return "a value in the request is out of its range";
  case fault::busy:
    return "the board is busy: ask again later";
  case fault::update_failed:
    return "the new firmware could not be stored on the board";
  }
  return "unknown error";
}

// A byte count written, or why nothing usable was.
using size_result = std::expected<std::size_t, error>;
// A decoded value, or why the input was refused.
using status = std::expected<void, error>;

} // namespace vtr::hatproto
