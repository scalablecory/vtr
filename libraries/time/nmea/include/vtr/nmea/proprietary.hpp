// Proprietary sentences ($P + a three-character manufacturer + the manufacturer's type):
// the generic view any of them can be read with, and the extension point for typed
// decoders (see pstm.hpp for ST's).
//
// A typed decoder for a proprietary sentence is a function
// `decoded<T> decode_x(const parsed& p)` that checks `is_proprietary(p, "STM", "X")`, then
// reads `p.fields` with a `field_reader` (fields.hpp) in the order the manufacturer's
// document gives, and returns `reader.result(value)`. Field layouts come from a
// cited document, never from guesses.
#pragma once

#include <string_view>

#include <vtr/nmea/fields.hpp>

namespace vtr::nmea {

struct proprietary {
  std::string_view manufacturer; // "STM"
  std::string_view type;         // "PPSDATA" in "$PSTMPPSDATA"
  fields_view fields;
};

constexpr bool is_proprietary(const parsed& p, std::string_view manufacturer,
                              std::string_view type) noexcept {
  return p.proprietary && p.manufacturer == manufacturer && p.type == type;
}

constexpr decoded<proprietary> as_proprietary(const parsed& p) noexcept {
  if (!p.proprietary)
    return std::unexpected(decode_error{errc::wrong_sentence});
  return proprietary{p.manufacturer, p.type, p.fields};
}

} // namespace vtr::nmea
