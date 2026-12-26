// What can be wrong with JSON text, a number's range or an output buffer (RFC 8259).
// Every one is a value, never a throw: a peer sends JSON at line rate (decision 0096 item
// 4), and a full buffer or a NaN is an outcome the caller maps (decision 0108 item 5: a
// 400, 413 or 500). `domain_of` and `to_errc` are here so a caller that does want to
// throw one (a configuration file it cannot start without) can `vtr::raise` it.
#pragma once

#include <cstdint>
#include <vtr/core/failure.hpp>

namespace vtr::json {

// Why a text was refused, a number did not convert, or the writer stopped.
enum class error : std::uint8_t {
  unexpected_character = 1, // a byte the grammar does not allow here (RFC 8259 2)
  unexpected_end,           // the text ended inside a value, or held no value
  invalid_number,           // a number outside RFC 8259 6's grammar ("01", "1.", "-", "1e")
  control_character,        // U+0000 to U+001F unescaped inside a string (RFC 8259 7)
  invalid_escape,           // `\` not followed by one of `"\/bfnrtu`, or `\u` without 4 hex digits
  unpaired_surrogate,       // a `\u` high surrogate without its low one, or a low one alone
  invalid_utf8,             // ill-formed UTF-8 (RFC 8259 8.1; Unicode 15.0 Table 3-7)
  too_deep,                 // more nested arrays and objects than the reader's max_depth
  trailing_content,         // anything but whitespace after the one top-level value
  not_integer,              // a number with a fraction or exponent, asked for as an integer
  out_of_range,             // a number outside the asked type's range (a double's included)
  overflow,                 // the output buffer is full (writer, unescape, pointer)
  not_finite,               // the writer was given a NaN or an infinity (RFC 8259 6)
  // A text that is JSON but does not match a described type (bind.hpp, decision 0108
  // item 5):
  wrong_type,       // a value of another JSON type than the member's (`null` included)
  missing_member,   // a required member is absent
  duplicate_member, // a member named twice in one object
  unknown_member,   // a member the type does not describe, which it refuses
  too_long,         // an array or string with more elements than a json::bounded holds
  // An enumeration (names.hpp):
  unknown_name,  // a text that is none of the enumeration's names
  unnamed_value, // the writer was given a value of it that has no name
};

// As `describe` below, but "unknown" for an enumeration's two codes: for a library that knows
// it has no enumeration, whose programs then do not hold these texts.
constexpr const char* describe_without_names(error code) noexcept {
  switch (code) {
  case error::unexpected_character:
    return "unexpected character";
  case error::unexpected_end:
    return "unexpected end of text";
  case error::invalid_number:
    return "invalid number";
  case error::control_character:
    return "unescaped control character in a string";
  case error::invalid_escape:
    return "invalid escape in a string";
  case error::unpaired_surrogate:
    return "unpaired UTF-16 surrogate in a \\u escape";
  case error::invalid_utf8:
    return "invalid UTF-8";
  case error::too_deep:
    return "nesting too deep";
  case error::trailing_content:
    return "content after the value";
  case error::not_integer:
    return "number is not an integer";
  case error::out_of_range:
    return "number out of range";
  case error::overflow:
    return "output buffer full";
  case error::not_finite:
    return "number is not finite";
  case error::wrong_type:
    return "value of the wrong type";
  case error::missing_member:
    return "required member missing";
  case error::duplicate_member:
    return "member named twice";
  case error::unknown_member:
    return "unknown member";
  case error::too_long:
    return "array or string too long";
  case error::unknown_name:
  case error::unnamed_value:
    break;
  }
  return "unknown";
}

// A static English description of `code` ("unknown" outside the enum): the `detail` of an
// RFC 9457 problem body, or a log line.
constexpr const char* describe(error code) noexcept {
  if (code == error::unknown_name)
    return "none of the names";
  if (code == error::unnamed_value)
    return "value without a name";
  return describe_without_names(code);
}

inline constexpr vtr::error_domain json_error_domain{
    "json", [](std::uint16_t detail) noexcept { return describe(static_cast<error>(detail)); }};
constexpr const vtr::error_domain& domain_of(error) noexcept { return json_error_domain; }

// Text errors, and a text that does not match its type, are `malformed`; a number outside its type
// is `out_of_range`; a full buffer is `no_buffer_space`; a non-finite number or a value without a
// name given to the writer is `invalid_argument`.
constexpr vtr::errc to_errc(error code) noexcept {
  switch (code) {
  case error::not_integer:
  case error::out_of_range:
    return vtr::errc::out_of_range;
  case error::overflow:
    return vtr::errc::no_buffer_space;
  case error::not_finite:
  case error::unnamed_value:
    return vtr::errc::invalid_argument;
  default:
    return vtr::errc::malformed;
  }
}

} // namespace vtr::json
