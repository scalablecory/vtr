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
};

constexpr const char* to_string(error e) noexcept {
  switch (e) {
  case error::no_room:
    return "no room";
  case error::too_long:
    return "too long";
  case error::truncated:
    return "truncated";
  case error::trailing:
    return "trailing bytes";
  case error::bad_count:
    return "bad count";
  case error::bad_value:
    return "bad value";
  case error::bad_syntax:
    return "bad syntax";
  case error::bad_checksum:
    return "bad checksum";
  }
  return "?";
}

// A byte count written, or why nothing usable was.
using size_result = std::expected<std::size_t, error>;
// A decoded value, or why the input was refused.
using status = std::expected<void, error>;

} // namespace vtr::hatproto
